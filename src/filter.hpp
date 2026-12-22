#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

#include "tal/controls.hpp"
#include "tal/event.hpp"
#include "tal/fs.hpp"

namespace twa {

enum class Matching { text, mask, pattern };

struct Filtering {
    Matching matching = Matching::text;
    bool cased = false;
    bool unmarked = false;
    bool inverted = false;
    bool folders = false;
    bool deep = false;

    friend bool operator==(const Filtering&, const Filtering&) = default;
};

[[nodiscard]] std::string fault_said(std::regex_constants::error_type fault);

[[nodiscard]] std::string_view matching_name(Matching one);

[[nodiscard]] Matching matching_of(std::string_view name);

struct Filtered : tal::Event {
    explicit Filtered(Filtering given) : how(given) {}

    Filtering how;
};

class Filter {
public:
    Filter() = default;

    Filter(std::string text, Filtering how);

    [[nodiscard]] const std::string& text() const { return text_; }

    [[nodiscard]] const Filtering& how() const { return how_; }

    [[nodiscard]] bool empty() const { return text_.empty(); }

    [[nodiscard]] std::optional<std::regex_constants::error_type> fault() const { return fault_; }

    [[nodiscard]] std::optional<std::vector<tal::Mark>> found(std::string_view name) const;

    [[nodiscard]] bool admits(const tal::fs::Entry& one) const;

    [[nodiscard]] bool names(const tal::fs::Entry& one) const;

private:
    struct Seen {
        std::wstring units;
        std::vector<std::size_t> at;
    };

    [[nodiscard]] Seen seen(std::string_view name) const;

    std::string text_;
    Filtering how_;
    std::wstring wanted_;
    std::shared_ptr<const std::wregex> pattern_;
    std::optional<std::regex_constants::error_type> fault_;
};

}
