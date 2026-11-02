#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "talcite/mark.hpp"
#include "talcite/skin.hpp"
#include "twa/match.hpp"

namespace twa::ui {

struct Inked {
    std::string text;
    std::vector<talcite::ui::Mark> marks;

    void add(std::string_view piece, const std::string& role = {});

    void add(const Inked& more);
};

enum class Ground : std::uint8_t { source, name, asking, none };

struct Sureness {
    Ground ground = Ground::none;
    shelf::Confidence level = shelf::Confidence::minimal;
};

inline constexpr std::size_t meter_cells = 5;

[[nodiscard]] Inked metered(const Sureness& one, const talcite::ui::Skin& skin, std::size_t beat);

[[nodiscard]] std::string sure_word(const Sureness& one);

[[nodiscard]] std::string pending_key(std::size_t beat);

[[nodiscard]] std::string pending_glyph(const talcite::ui::Skin& skin, std::size_t beat);

}
