#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <vector>

#include "tal/event.hpp"
#include "tal/json.hpp"
#include "tal/node.hpp"

#include "pane.hpp"
#include "view.hpp"

namespace twa {

enum class Side { left, right, up, down };

class Workspace : public tal::Node {
public:
    Workspace();

    void hold(std::shared_ptr<tal::Node> root);

    [[nodiscard]] std::vector<Pane*> panes() const;

    [[nodiscard]] Pane* active() const;

    void activate(Pane& pane);

    Pane& split(Pane& pane, Side side, std::shared_ptr<View> view);

    bool close(Pane& pane);

    bool focus(std::size_t number);

    bool focus(Side side);

    void next(bool back);

    [[nodiscard]] tal::json::Value saved() const;

private:
    void hooked(Pane& pane);

    void renumbered();

    void lit(const Pane* pane);

    [[nodiscard]] tal::Area placed(const tal::Node& one) const;

    std::weak_ptr<tal::Node> active_;
    std::map<const Pane*, tal::Hook> emptied_;
    tal::Hooks hooks_;
};

}
