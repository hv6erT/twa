#include "topbar.hpp"

#include <memory>
#include <string>

#include "tal/surface.hpp"
#include "tal/text.hpp"

#include "carried.hpp"
#include "pane.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The words of "⊞ Layout", a space on each side.
std::string layout_said() { return " ⊞ " + said::top::layout() + " "; }

// The words of "✕ Close", a space on each side.
std::string close_said() { return " ✕ " + said::top::close() + " "; }

}

// The bar over the panes, in the class "top": "⊞ Layout" (the part "layout") a cell from its right
// end, after its key (`shortcut`, in the part "key"), which a click on either asks for
// (`LayoutAsked`); while a card is carried (`carrying`), "✕ Close" (the part "close", in the state
// `current` while the card is over it) three cells left of that. A card dropped on "✕ Close" is to
// be closed (`CloseAsked`); one carried over "⊞ Layout" asks for the window of the layouts with
// it (`LayoutAsked`, once while it is carried), to be put in a pane of the layout picked.
TopBar::TopBar() {
    classes({"top"});

    hooks_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        const std::optional<tal::Spot> here = local(what.screen);

        if (!here || !inside(layout_span(), here->x)) return;

        what.take();

        LayoutAsked asked;

        notified(asked);
    }));

    hooks_.add(on<tal::DragOver>([this](tal::DragOver& what) {
        const auto* load = dynamic_cast<const CardCarried*>(what.carried.get());
        const std::optional<tal::Spot> here = local(what.screen);
        const std::optional<Span> close = close_span();
        const bool over = load != nullptr && !load->card.expired() && here && close && inside(*close, here->x);

        if (load != nullptr && !load->card.expired() && here && inside(layout_span(), here->x) && !offered_) {
            offered_ = true;

            LayoutAsked asked{load->card};

            notified(asked);

            return;
        }

        if (over != lit_) {
            lit_ = over;
            repaint();
        }

        if (over) what.accept(*this);
    }));

    hooks_.add(on<tal::Dropped>([this](tal::Dropped& what) {
        const auto* load = dynamic_cast<const CardCarried*>(what.carried.get());
        const std::shared_ptr<Card> card = load != nullptr ? load->card.lock() : nullptr;

        unlit();

        if (card == nullptr) return;

        CloseAsked asked{*card};

        notified(asked);
    }));
}

// Shows "✕ Close" while a card is carried, and not otherwise.
void TopBar::carrying(bool on) {
    if (on == carrying_) return;

    carrying_ = on;
    offered_ = false;
    relayout();
}

// What is carried is no longer over "✕ Close".
void TopBar::unlit() {
    if (!lit_) return;

    lit_ = false;
    repaint();
}

// Shows `key`, the key of the window of the layouts, before "⊞ Layout"; none shows nothing.
void TopBar::shortcut(std::optional<tal::Key> key) {
    key_ = key;
    relayout();
}

// The bar in the language spoken now: its words measured again.
void TopBar::respoken() { relayout(); }

// As wide as the key and "⊞ Layout" with a cell after them, and "✕ Close" with three cells before
// the key while a card is carried.
tal::Size TopBar::measure(tal::Limits room) const {
    (void)room;

    const int layout = tal::text::width(key_said() + layout_said(), rendering()) + 1;

    return tal::Size{carrying_ ? layout + tal::text::width(close_said(), rendering()) + 3 : layout, 1};
}

// The bar's look across, the key and "⊞ Layout" and, while a card is carried, "✕ Close".
void TopBar::paint(tal::Canvas& onto) const {
    onto.fill(tal::Area{{0, 0}, onto.size()}, look());

    const Span layout = layout_span();
    const int x = layout.x + onto.put({layout.x, 0}, key_said(), look("key"));

    (void)onto.put({x, 0}, layout_said(), look("layout"));

    if (const std::optional<Span> close = close_span()) {
        tal::States states;

        states.set(tal::State::current, lit_);
        (void)onto.put({close->x, 0}, close_said(), look("close", states));
    }
}

// Where the key and "⊞ Layout" stand: a cell from the right end.
TopBar::Span TopBar::layout_span() const {
    const int wide = tal::text::width(key_said() + layout_said(), rendering());

    return Span{area().size.wide - wide - 1, wide};
}

// Where "✕ Close" stands, three cells left of the key, so that a card is not dropped on it by a
// slip, while a card is carried; else none.
std::optional<TopBar::Span> TopBar::close_span() const {
    if (!carrying_) return std::nullopt;

    const int wide = tal::text::width(close_said(), rendering());

    return Span{layout_span().x - wide - 3, wide};
}

// The key of the window of the layouts as the bars write it ("F8"), or nothing.
std::string TopBar::key_said() const { return key_ ? tal::to_string(*key_) : std::string{}; }

// Whether the column `x` lies in `one`.
bool TopBar::inside(const Span& one, int x) { return x >= one.x && x < one.x + one.wide; }

}
