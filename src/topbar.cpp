#include "topbar.hpp"

#include <memory>
#include <string>

#include "tal/surface.hpp"
#include "tal/text.hpp"

#include "carried.hpp"
#include "said.hpp"

namespace twa {

namespace {

// The words of "⊞ Layout", a space on each side.
std::string layout_said() { return " ⊞ " + said::top::layout() + " "; }

}

// The bar over the panes, in the class "top": "⊞ Layout" (the part "layout") a cell from its right
// end, after its key (`show_shortcut`, in the part "key"), which a click on either asks for
// (`LayoutAsked`). A card carried over "⊞ Layout" is taken there, the words by the pointer saying
// the layouts; held over it for 800 ms, filling from the left meanwhile (the part "spring"), or
// dropped on it, it asks for the window of the layouts with it (`LayoutAsked`, once while it is
// carried, `set_carrying`), to be put in a pane of the layout picked.
TopBar::TopBar() {
    set_classes({"top"});

    hooks_.add(on<tal::MouseEvent>([this](tal::MouseEvent& what) {
        if (what.press != tal::Press::click || what.button != tal::MouseButton::left) return;

        const std::optional<tal::Spot> here = local(what.screen);

        if (!here || !inside(layout_span(), here->x)) return;

        what.take();

        LayoutAsked asked;

        notify(asked);
    }));

    hooks_.add(on<tal::DragOver>([this](tal::DragOver& what) {
        auto* load = dynamic_cast<CardCarried*>(what.carried.get());
        const std::optional<tal::Spot> here = local(what.screen);

        if (load == nullptr || load->card.expired() || !here || !inside(layout_span(), here->x) || offered_) {
            end_spring();

            return;
        }

        what.accept(*this);
        load->set_aim(said::drag::layouts(), Aiming::target, ticks_ > 0);

        if (spring_.waiting()) return;

        tal::Document* in = document();

        if (in == nullptr) return;

        waiting_ = load->card;
        spring_ = in->after(spring_step, [this](tal::Timer& self) { tick(self); });
    }));

    hooks_.add(on<tal::Dropped>([this](tal::Dropped& what) {
        const auto* load = dynamic_cast<const CardCarried*>(what.carried.get());

        end_spring();

        if (load == nullptr || load->card.expired() || offered_) return;

        offered_ = true;

        LayoutAsked asked{load->card};

        notify(asked);
    }));
}

// A step of the wait over "⊞ Layout": it fills further and the words by the pointer say it is
// about to open; after the last step it asks for the window of the layouts with the card. The
// card no longer over it (the bar no longer taking it) ends the wait.
void TopBar::tick(tal::Timer& self) {
    const std::shared_ptr<Card> card = waiting_.lock();

    if (card == nullptr || !states().has(tal::State::drag) || offered_) {
        end_spring();

        return;
    }

    if (++ticks_ < spring_steps) {
        repaint();
        self.restart(spring_step);

        if (tal::Document* in = document()) in->follow_shift();

        return;
    }

    end_spring();
    offered_ = true;

    LayoutAsked asked{card};

    notify(asked);
}

// The wait over "⊞ Layout" given up, its filling gone.
void TopBar::end_spring() {
    if (ticks_ > 0) repaint();

    spring_ = tal::Timer{};
    waiting_.reset();
    ticks_ = 0;
}

// Whether a card is carried: each carrying asks for the layouts once at most, and a wait over
// "⊞ Layout" ends with it.
void TopBar::set_carrying(bool on) {
    carrying_ = on;
    offered_ = false;

    if (!on) end_spring();
}

// Shows `key`, the key of the window of the layouts, before "⊞ Layout"; none shows nothing.
void TopBar::show_shortcut(std::optional<tal::Key> key) {
    key_ = key;
    relayout();
}

// The bar in the language spoken now: its words measured again.
void TopBar::reword() { relayout(); }

// As wide as the key and "⊞ Layout" with a cell after them.
tal::Size TopBar::measure(tal::Limits room) const {
    (void)room;

    return tal::Size{tal::text::width(key_said() + layout_said(), rendering()) + 1, 1};
}

// The bar's look across, the key and "⊞ Layout", filled from the left as far as a card waiting over
// it has waited.
void TopBar::paint(tal::Canvas& onto) const {
    onto.fill(tal::Area{{0, 0}, onto.size()}, look());

    const Span layout = layout_span();
    const int x = layout.x + onto.put({layout.x, 0}, key_said(), look("key"));
    const int wide = onto.put({x, 0}, layout_said(), look("layout"));

    if (ticks_ > 0) onto.shade(tal::Area{{x, 0}, {wide * ticks_ / spring_steps, 1}}, look("spring"));
}

// Where the key and "⊞ Layout" stand: a cell from the right end.
TopBar::Span TopBar::layout_span() const {
    const int wide = tal::text::width(key_said() + layout_said(), rendering());

    return Span{area().size.wide - wide - 1, wide};
}

// The key of the window of the layouts as the bars write it ("F9"), or nothing.
std::string TopBar::key_said() const { return key_ ? tal::to_string(*key_) : std::string{}; }

// Whether the column `x` lies in `one`.
bool TopBar::inside(const Span& one, int x) { return x >= one.x && x < one.x + one.wide; }

}
