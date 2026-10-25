#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace twa::ui {

class QuickSearch {
public:
    [[nodiscard]] bool active() const { return active_; }

    [[nodiscard]] const std::string& text() const { return text_; }

    void start();

    void stop();

    [[nodiscard]] std::optional<std::size_t> typed(std::string given, const std::vector<std::string>& lows, std::size_t first,
                                                   std::optional<std::size_t> now);

    [[nodiscard]] std::optional<std::size_t> next(const std::vector<std::string>& lows, std::size_t first,
                                                  std::optional<std::size_t> now) const;

private:
    std::string text_;
    bool active_ = false;
};

}
