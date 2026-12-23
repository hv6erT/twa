#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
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
    bool conditioned = false;

    friend bool operator==(const Filtering&, const Filtering&) = default;
};

struct Conditions {
    std::string content{};
    std::string least{};
    std::string most{};
    std::string since{};
    std::string until{};

    [[nodiscard]] bool empty() const { return content.empty() && least.empty() && most.empty() && since.empty() && until.empty(); }

    friend bool operator==(const Conditions&, const Conditions&) = default;
};

enum class Unreadable { none, least, most, since, until };

[[nodiscard]] std::optional<std::uint64_t> size_given(std::string_view text);

[[nodiscard]] std::optional<std::chrono::system_clock::time_point> moment_given(std::string_view text, std::chrono::system_clock::time_point now, bool through);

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

    Filter(std::string text, Filtering how, Conditions conditions = {}, std::chrono::system_clock::time_point now = std::chrono::system_clock::now());

    [[nodiscard]] const std::string& text() const { return text_; }

    [[nodiscard]] const Filtering& how() const { return how_; }

    [[nodiscard]] const Conditions& conditions() const { return conditions_; }

    [[nodiscard]] bool empty() const { return text_.empty() && conditions_.empty(); }

    [[nodiscard]] std::optional<std::regex_constants::error_type> fault() const { return fault_; }

    [[nodiscard]] std::optional<std::regex_constants::error_type> content_fault() const { return content_ != nullptr ? content_->fault() : std::nullopt; }

    [[nodiscard]] Unreadable unreadable() const { return unreadable_; }

    [[nodiscard]] bool sound() const { return !fault() && !content_fault() && unreadable_ == Unreadable::none; }

    [[nodiscard]] bool searches_contents() const { return content_ != nullptr; }

    [[nodiscard]] std::optional<std::vector<tal::Mark>> found_in(std::string_view line) const;

    [[nodiscard]] std::optional<std::vector<tal::Mark>> found(std::string_view name) const;

    struct Reach {
        std::size_t from = 0;
        std::size_t upto = 0;
    };

    [[nodiscard]] std::vector<std::vector<Reach>> matches(std::string_view name) const;

    [[nodiscard]] bool admits(const tal::fs::Entry& one) const;

    [[nodiscard]] bool keeps(const tal::fs::Entry& one) const;

    [[nodiscard]] bool fits(const tal::fs::Entry& one) const;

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
    Conditions conditions_;
    std::shared_ptr<const Filter> content_;
    std::optional<std::uint64_t> least_;
    std::optional<std::uint64_t> most_;
    std::optional<std::chrono::system_clock::time_point> since_;
    std::optional<std::chrono::system_clock::time_point> until_;
    Unreadable unreadable_ = Unreadable::none;
};

}
