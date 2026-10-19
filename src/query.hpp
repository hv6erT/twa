#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace twa::ui {

class Query {
public:
    struct Score {
        std::size_t matched = 0;
        int weight = 0;
    };

    struct Stretch {
        std::size_t from = 0;
        std::size_t upto = 0;
    };

    explicit Query(std::string_view asked);

    [[nodiscard]] bool empty() const { return words_.empty(); }

    [[nodiscard]] std::size_t words() const { return words_.size(); }

    [[nodiscard]] Score scored(std::string_view title, std::string_view terms, std::string_view text) const;

    [[nodiscard]] std::vector<Stretch> found(std::string_view text) const;

private:
    std::vector<std::u32string> words_;
};

}
