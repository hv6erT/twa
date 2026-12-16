#pragma once

#include <cstddef>
#include <optional>

#include "tal/event.hpp"
#include "tal/layout.hpp"
#include "tal/node.hpp"
#include "tal/views.hpp"

namespace twa {

class Viewport : public tal::Scrollable {
public:
    Viewport();

    [[nodiscard]] std::size_t extent() const override { return extent_; }

    [[nodiscard]] std::size_t window() const override { return window_; }

    [[nodiscard]] std::size_t top() const override { return top_; }

    void set_top(std::size_t row) override;

    void watch(tal::Node& one);

    void reveal(const tal::Node& one, std::optional<int> row = std::nullopt);

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void arrange(tal::Area inside) override;

private:
    [[nodiscard]] tal::Node* content() const;

    [[nodiscard]] std::optional<int> depth(const tal::Node& one) const;

    void tell_scrolled();

    std::size_t extent_ = 0;
    std::size_t window_ = 0;
    std::size_t top_ = 0;
    tal::Hooks hooks_;
};

}
