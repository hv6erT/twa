#pragma once

#include <memory>

#include "tal/action.hpp"
#include "tal/event.hpp"
#include "tal/node.hpp"

namespace twa {

class Shortcut : public tal::Node {
public:
    explicit Shortcut(std::shared_ptr<tal::Action> one);

    [[nodiscard]] tal::Action& action() const { return *action_; }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void paint(tal::Canvas& onto) const override;

private:
    std::shared_ptr<tal::Action> action_;
    tal::Hooks hooks_;
};

}
