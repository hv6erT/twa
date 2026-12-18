#pragma once

#include <memory>
#include <optional>
#include <string>

#include "tal/document.hpp"
#include "tal/event.hpp"
#include "tal/geometry.hpp"
#include "tal/key.hpp"
#include "tal/node.hpp"

#include "card.hpp"

namespace twa {

struct LayoutAsked : tal::Event {
    explicit LayoutAsked(std::weak_ptr<Card> held = {}) : card(std::move(held)) {}

    std::weak_ptr<Card> card;
};

class TopBar : public tal::Node {
public:
    TopBar();

    void set_carrying(bool on);

    [[nodiscard]] bool carrying() const { return carrying_; }

    void show_shortcut(std::optional<tal::Key> key);

    void reword();

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void paint(tal::Canvas& onto) const override;

private:
    struct Span {
        int x = 0;
        int wide = 0;
    };

    [[nodiscard]] std::string key_said() const;

    [[nodiscard]] Span layout_span() const;

    [[nodiscard]] static bool inside(const Span& one, int x);

    void tick(tal::Timer& self);

    void end_spring();

    std::optional<tal::Key> key_;
    bool carrying_ = false;
    bool offered_ = false;
    std::weak_ptr<Card> waiting_;
    tal::Timer spring_;
    int ticks_ = 0;
    tal::Hooks hooks_;
};

}
