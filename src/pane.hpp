#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>

#include "tal/event.hpp"
#include "tal/json.hpp"
#include "tal/menu.hpp"

#include "view.hpp"

namespace twa {

struct Emptied : tal::Event {};

class Pane : public tal::Tabs {
public:
    Pane();

    View& open(std::shared_ptr<View> view, std::optional<std::size_t> at = std::nullopt);

    void close(std::size_t which);

    [[nodiscard]] View* view(std::size_t which) const;

    [[nodiscard]] View* shown_view() const;

    void number(std::size_t one);

    void active(bool on);

    [[nodiscard]] tal::json::Value saved() const;

    tal::Property<bool> kept{*this, tal::Effect::none, false};

private:
    std::map<const View*, tal::Hook> titles_;
    tal::Hooks hooks_;
};

}
