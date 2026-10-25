#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "twa/order.hpp"

namespace twa::ui {

class QuickFilter {
public:
    [[nodiscard]] bool active() const { return before_.has_value(); }

    [[nodiscard]] const std::string& text() const { return text_; }

    void start(Filter now);

    [[nodiscard]] std::optional<Filter> typed(std::string given);

    [[nodiscard]] std::optional<Filter> ended();

private:
    std::string text_;
    std::optional<Filter> before_;
};

[[nodiscard]] std::string phrased(std::string_view text);

[[nodiscard]] std::optional<std::string> phrase_of(std::string_view pattern);

}
