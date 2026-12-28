#include "panewords.hpp"

#include "said.hpp"

namespace twa {

namespace {

// What the panes, the layouts and the bin say, in the language spoken as they say it.
class PaneWords : public tal::workspace::Words {
public:
    // The button of an empty pane.
    [[nodiscard]] std::string open_card() const override { return said::panes::open(); }

    // Over a pane that would take the card.
    [[nodiscard]] std::string move_here() const override { return said::choose::move_here(); }

    // Over the pane the card is in.
    [[nodiscard]] std::string already_here() const override { return said::choose::already(); }

    // By the pointer, a card over a pane.
    [[nodiscard]] std::string to_pane(std::size_t number) const override { return said::drag::pane(std::to_string(number)); }

    // Over the half of a pane a card would get as a pane of its own.
    [[nodiscard]] std::string make_pane() const override { return said::choose::new_pane(); }

    // By the pointer, a card near the edge `side` of a pane.
    [[nodiscard]] std::string to_new_pane(tal::workspace::Side side) const override {
        switch (side) {
            case tal::workspace::Side::left: return said::drag::new_left();
            case tal::workspace::Side::right: return said::drag::new_right();
            case tal::workspace::Side::up: return said::drag::new_up();
            case tal::workspace::Side::down: return said::drag::new_down();
        }

        return {};
    }

    // By the pointer, a card over "⊞ Layout".
    [[nodiscard]] std::string to_layouts() const override { return said::drag::layouts(); }

    // By the pointer, a card over a cell of the gallery.
    [[nodiscard]] std::string to_cell(std::size_t layout, std::size_t cell) const override { return said::drag::seat(std::to_string(layout), std::to_string(cell)); }

    // By the pointer, a card over the bin.
    [[nodiscard]] std::string closing() const override { return said::drag::closing(); }

    // The bin while a card is carried.
    [[nodiscard]] std::string close_card() const override { return said::bin::close(); }

    // The field over the panes.
    [[nodiscard]] std::string layout() const override { return said::top::layout(); }

    // The title of the gallery.
    [[nodiscard]] std::string layouts() const override { return said::layouts::title(); }

    // A new pane in the gallery.
    [[nodiscard]] std::string new_pane() const override { return said::layouts::empty(); }

    // The title of the gallery that puts a card somewhere.
    [[nodiscard]] std::string placing(const std::string& card) const override { return said::layouts::placing(card); }

    // What to do in that gallery.
    [[nodiscard]] std::string placing_hint() const override { return said::layouts::place_hint(); }
};

}

// The words of the panes, one for all of twa.
std::shared_ptr<const tal::workspace::Words> pane_words() {
    static const std::shared_ptr<const tal::workspace::Words> made = std::make_shared<PaneWords>();

    return made;
}

// The name of the layout `id` as people read it ("Two side by side"); `id` itself for one twa does
// not know.
std::string named_layout(std::string_view id) {
    if (id == "one") return said::layouts::names::one();

    if (id == "cols2") return said::layouts::names::cols2();

    if (id == "rows2") return said::layouts::names::rows2();

    if (id == "left1") return said::layouts::names::left1();

    if (id == "top1") return said::layouts::names::top1();

    if (id == "cols3") return said::layouts::names::cols3();

    if (id == "grid4") return said::layouts::names::grid4();

    if (id == "left3") return said::layouts::names::left3();

    return std::string{id};
}

}
