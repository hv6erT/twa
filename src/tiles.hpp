#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "tal/event.hpp"
#include "tal/geometry.hpp"
#include "tal/node.hpp"
#include "tal/style.hpp"
#include "tal/surface.hpp"
#include "tal/views.hpp"

#include "options.hpp"

namespace twa {

struct TileChosen : tal::Event {
    explicit TileChosen(std::size_t given) : which(given) {}

    std::size_t which;
};

class Tiles : public tal::Scrollable {
public:
    explicit Tiles(tal::Size inside);

    tal::Property<std::size_t> at{*this, tal::Effect::paint, 0};
    tal::Property<bool> reorderable{*this, tal::Effect::none, false};

    [[nodiscard]] virtual std::size_t count() const = 0;

    [[nodiscard]] std::size_t across() const;

    [[nodiscard]] std::optional<std::size_t> under(tal::Spot screen) const;

    [[nodiscard]] tal::Area tile(std::size_t which) const;

    void refresh();

    [[nodiscard]] std::size_t extent() const override;

    [[nodiscard]] std::size_t window() const override;

    [[nodiscard]] std::size_t top() const override;

    void set_top(std::size_t row) override;

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void arrange(tal::Area inside) override;

    void paint(tal::Canvas& onto) const override;

    virtual void draw_tile(tal::Canvas& inside, std::size_t which, tal::States states) const = 0;

    [[nodiscard]] virtual std::string caption(std::size_t which) const = 0;

    [[nodiscard]] virtual std::string tag(std::size_t which) const;

    [[nodiscard]] virtual bool marked(std::size_t which) const = 0;

    [[nodiscard]] virtual bool numbered() const;

    [[nodiscard]] virtual bool faded() const;

private:
    [[nodiscard]] std::size_t across_in(int wide) const;

    [[nodiscard]] std::size_t nearest(tal::Spot screen) const;

    [[nodiscard]] std::size_t standing(std::size_t place) const;

    bool carry(const tal::MouseEvent& what);

    void follow_cursor();

    void tell_scrolled();

    tal::Size inside_;
    std::size_t top_ = 0;
    std::size_t window_ = 1;
    std::optional<std::size_t> lifting_;
    std::optional<std::size_t> landing_;
    bool dropped_ = false;
    tal::Hooks hooks_;
};

class SkinTiles : public Tiles {
public:
    explicit SkinTiles(const Options& options);

    [[nodiscard]] std::size_t count() const override;

protected:
    void draw_tile(tal::Canvas& inside, std::size_t which, tal::States states) const override;

    [[nodiscard]] std::string caption(std::size_t which) const override;

    [[nodiscard]] std::string tag(std::size_t which) const override;

    [[nodiscard]] bool marked(std::size_t which) const override;

private:
    const Options& options_;
};

class LayoutTiles : public Tiles {
public:
    explicit LayoutTiles(const Options& options);

    [[nodiscard]] std::size_t count() const override;

protected:
    void draw_tile(tal::Canvas& inside, std::size_t which, tal::States states) const override;

    [[nodiscard]] std::string caption(std::size_t which) const override;

    [[nodiscard]] bool marked(std::size_t which) const override;

    [[nodiscard]] bool numbered() const override;

    [[nodiscard]] bool faded() const override;

private:
    const Options& options_;
};

}
