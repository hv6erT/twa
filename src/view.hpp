#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string_view>

#include "tal/geometry.hpp"
#include "tal/node.hpp"
#include "tal/views.hpp"

#include "card.hpp"

namespace twa {

class View : public tal::Node {
public:
    explicit View(std::shared_ptr<Card> card);

    [[nodiscard]] Card& card() const { return *card_; }

    virtual void focus_in() = 0;

    [[nodiscard]] virtual tal::List* scroller() const;

    [[nodiscard]] virtual std::optional<tal::Area> scrolled_rows() const;

private:
    std::shared_ptr<Card> card_;
};

[[nodiscard]] std::string_view spinner_frame(std::size_t tick);

}
