#pragma once

#include "tal/geometry.hpp"
#include "tal/node.hpp"

namespace twa {

class Alternate : public tal::Node {
public:
    Alternate();

    void choose(tal::Node& one);

    [[nodiscard]] tal::Node* chosen() const { return chosen_; }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void arrange(tal::Area inside) override;

private:
    tal::Node* chosen_ = nullptr;
};

}
