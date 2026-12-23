#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "tal/drawing.hpp"
#include "tal/event.hpp"
#include "tal/geometry.hpp"
#include "tal/node.hpp"

namespace twa {

class Segments : public tal::Node {
public:
    explicit Segments(std::vector<std::string> options, std::size_t which = 0);

    tal::Property<std::size_t> chosen;

    [[nodiscard]] const std::vector<std::string>& options() const { return options_; }

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void paint(tal::Canvas& onto) const override;

private:
    std::vector<std::string> options_;
    tal::Hooks heard_;
};

}
