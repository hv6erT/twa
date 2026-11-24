#pragma once

#include <memory>
#include <string>

#include "tal/event.hpp"
#include "tal/json.hpp"
#include "tal/node.hpp"

namespace twa {

struct Retitled : tal::Event {};

class View : public tal::Node {
public:
    [[nodiscard]] virtual std::string kind() const = 0;

    [[nodiscard]] virtual std::string title() const = 0;

    [[nodiscard]] virtual tal::json::Value saved() const = 0;

    [[nodiscard]] virtual std::shared_ptr<View> twin() const = 0;

    virtual void focus_in() = 0;

protected:
    void retitled();
};

}
