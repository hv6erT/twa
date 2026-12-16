#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "tal/controls.hpp"
#include "tal/views.hpp"

#include "folder.hpp"
#include "shelving.hpp"

namespace twa {

class FolderView::Grid : public tal::Table {
public:
    explicit Grid(FolderView& owner);

    void carry(std::shared_ptr<tal::Carried> carried);

    void aim(std::optional<std::size_t> row);

    [[nodiscard]] std::optional<std::size_t> aimed() const;

    [[nodiscard]] std::optional<std::size_t> row_at(tal::Spot screen) const;

    [[nodiscard]] bool below(tal::Spot screen) const;

    [[nodiscard]] std::optional<tal::Area> rows_area() const;

    [[nodiscard]] std::optional<bool> leaning_at(tal::Spot screen) const;

    void set_spring(double done);

protected:
    void click_row(std::size_t row, int x) override;

    void draw_row(tal::Canvas& onto, std::size_t row, tal::States states) const override;

private:
    struct Hold {
        tal::Spot at;
        std::size_t row = 0;
    };

    FolderView& owner_;
    tal::Mods mods_;
    std::size_t anchor_ = 0;
    std::optional<Hold> pressed_;
    std::optional<std::size_t> aim_;
    double spring_ = 0;
    tal::Hooks held_;
};

class FolderView::Signed : public tal::Model {
public:
    explicit Signed(FolderView& owner);

    [[nodiscard]] std::size_t rows() const override;

    [[nodiscard]] tal::Entry entry(std::size_t row, std::size_t column) const override;

private:
    FolderView& owner_;
    tal::Hook told_;
};

class FolderView::Crumbs : public tal::Node {
public:
    explicit Crumbs(FolderView& owner);

    void set(const tal::Path& folder);

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void paint(tal::Canvas& onto) const override;

private:
    struct Span {
        std::size_t piece = 0;
        int from = 0;
        int to = 0;
    };

    [[nodiscard]] std::vector<Span> spans(int wide) const;

    FolderView& owner_;
    std::vector<std::pair<std::string, tal::Path>> pieces_;
    tal::Hooks hooks_;
};

class FolderView::Tally : public tal::Node {
public:
    explicit Tally(FolderView& owner);

    void show_tally();

protected:
    [[nodiscard]] tal::Size measure(tal::Limits room) const override;

    void paint(tal::Canvas& onto) const override;

private:
    struct Span {
        Standing standing = Standing::placed;
        int from = 0;
        int to = 0;
    };

    [[nodiscard]] static std::string under(const Recognition& known);

    [[nodiscard]] static std::string said_of(Standing one, std::size_t many);

    [[nodiscard]] std::vector<Span> spans() const;

    FolderView& owner_;
    tal::Hooks hooks_;
};

}
