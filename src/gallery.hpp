#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "tal/event.hpp"
#include "tal/node.hpp"
#include "tal/window.hpp"

namespace twa {

[[nodiscard]] std::string named_layout(std::string_view id);

struct LayoutPicked : tal::Event {
    LayoutPicked(std::string given, std::optional<std::size_t> place) : layout(std::move(given)), cell(place) {}

    std::string layout;
    std::optional<std::size_t> cell;
};

class Gallery : public tal::Node {
public:
    Gallery(std::vector<std::string> offered, std::string current, std::optional<std::string> carried = std::nullopt);

    tal::Property<std::size_t> at{*this, tal::Effect::paint, 0};

    [[nodiscard]] const std::string& current() const { return current_; }

    [[nodiscard]] const std::vector<std::string>& offered() const { return offered_; }

    [[nodiscard]] std::size_t lit() const;

    [[nodiscard]] std::optional<std::size_t> chosen() const;

    void pick(std::size_t which, std::optional<std::size_t> cell = std::nullopt);

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void paint(tal::Canvas& onto) const override;

private:
    struct Pointed {
        std::size_t tile = 0;
        std::optional<std::size_t> cell;

        friend bool operator==(const Pointed&, const Pointed&) = default;
    };

    [[nodiscard]] tal::Area tile(std::size_t which) const;

    [[nodiscard]] std::vector<tal::Area> cells_of(std::size_t which) const;

    [[nodiscard]] std::optional<Pointed> pointed_at(tal::Spot screen) const;

    std::vector<std::string> offered_;
    std::string current_;
    std::size_t had_ = 0;
    std::optional<std::size_t> cell_;
    std::optional<Pointed> pointed_;
    std::optional<std::string> carried_;
    tal::Hooks hooks_;
};

class LayoutsForm : public tal::Window {
public:
    LayoutsForm(std::vector<std::string> offered, std::string current, std::function<void(std::string, std::optional<std::size_t>)> chosen,
                std::optional<std::string> carried = std::nullopt);

    [[nodiscard]] Gallery& gallery() const { return *gallery_; }

    void focused();

private:
    std::function<void(std::string, std::optional<std::size_t>)> chosen_;
    Gallery* gallery_ = nullptr;
    tal::Hook standing_;
    tal::Hooks heard_;
};

}
