#pragma once

#include <memory>

#include "tal/node.hpp"

#include "card.hpp"

namespace twa {

class View : public tal::Node {
public:
    explicit View(std::shared_ptr<Card> card);

    [[nodiscard]] Card& card() const { return *card_; }

    virtual void focus_in() = 0;

private:
    std::shared_ptr<Card> card_;
};

}
