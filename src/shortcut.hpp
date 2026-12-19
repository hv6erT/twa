#pragma once

#include <memory>

#include "tal/action.hpp"
#include "tal/event.hpp"
#include "tal/node.hpp"

namespace twa {

class Shortcut : public tal::Node {
public:
    explicit Shortcut(std::shared_ptr<tal::Action> one, int roomy = 80);

    [[nodiscard]] tal::Action& action() const { return *action_; }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void paint(tal::Canvas& onto) const override;

private:
    [[nodiscard]] std::string key_of() const;

    std::shared_ptr<tal::Action> action_;
    int roomy_;
    tal::Hooks hooks_;
};

}
