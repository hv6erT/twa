#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include "decisions.hpp"

namespace twa::ui {

enum class Kind : std::uint8_t { library, layout, group, item, choice, file };

inline constexpr std::array<shelf::Layout, 5> layouts{shelf::Layout::plex, shelf::Layout::jellyfin, shelf::Layout::emby,
                                                      shelf::Layout::kodi, shelf::Layout::neutral};

struct Line {
    Kind kind = Kind::item;
    Group group = Group::decide;
    std::size_t item = 0;
    std::size_t index = 0;

    friend bool operator==(const Line&, const Line&) = default;
};

class Lines {
public:
    struct Change {
        std::size_t at = 0;
        std::size_t gone = 0;
        std::size_t came = 0;
    };

    struct Shape {
        std::array<std::vector<std::size_t>, groups.size()> items;
        std::array<bool, groups.size()> open{};
        bool headed = true;
        bool library = false;
    };

    [[nodiscard]] static Shape resting(const Decisions& decisions, bool library);

    explicit Lines(Shape shape);

    Lines(const Decisions& decisions, bool library);

    [[nodiscard]] std::size_t rows() const;

    [[nodiscard]] Line at(std::size_t row) const;

    [[nodiscard]] std::optional<std::size_t> row(const Line& line) const;

    [[nodiscard]] std::size_t nearest(const Line& aim) const;

    [[nodiscard]] std::size_t first() const;

    [[nodiscard]] std::optional<std::size_t> heading_after(std::size_t row) const;

    [[nodiscard]] std::optional<std::size_t> heading_before(std::size_t row) const;

    [[nodiscard]] bool library() const { return library_; }

    [[nodiscard]] bool open(Group group) const;

    [[nodiscard]] std::optional<std::size_t> opened() const { return opened_; }

    [[nodiscard]] std::size_t choices() const { return choices_; }

    [[nodiscard]] bool laying() const { return laying_; }

    [[nodiscard]] std::size_t unfolded(std::size_t item) const;

    [[nodiscard]] std::size_t steady() const;

    [[nodiscard]] Change opening(std::size_t item, std::size_t choices);

    [[nodiscard]] Change closing();

    [[nodiscard]] Change laid(bool open);

    [[nodiscard]] Change unfolding(std::size_t item, std::size_t files);

    [[nodiscard]] Change folding(Group group, bool open);

private:
    struct Block {
        Kind kind = Kind::item;
        Group group = Group::decide;
        std::size_t item = 0;
    };

    [[nodiscard]] std::size_t height(std::size_t block) const;

    [[nodiscard]] std::size_t before(std::size_t block) const;

    [[nodiscard]] std::size_t block_at(std::size_t row) const;

    [[nodiscard]] std::optional<std::size_t> visible(std::size_t item) const;

    void grown(std::size_t block);

    std::vector<Block> blocks_;
    std::vector<std::size_t> heights_;
    std::vector<std::size_t> sums_;
    std::vector<std::size_t> block_of_;
    std::array<std::optional<std::size_t>, groups.size()> heading_of_{};
    std::array<std::size_t, groups.size()> begin_of_{};
    std::array<std::size_t, groups.size()> end_of_{};
    std::array<bool, groups.size()> open_{};
    std::map<std::size_t, std::size_t> unfolded_;
    std::optional<std::size_t> opened_;
    std::size_t choices_ = 0;
    bool library_ = false;
    bool laying_ = false;
};

}
