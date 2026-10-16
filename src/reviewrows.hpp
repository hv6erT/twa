#pragma once

#include <cstddef>
#include <optional>
#include <string>

#include "talcite/skin.hpp"
#include "talcite/table.hpp"
#include "twa/lang.hpp"
#include "twa/plan.hpp"

#include "review.hpp"

namespace twa::ui {

struct ListLine {
    std::optional<Section> heading;
    std::size_t item = 0;

    friend bool operator==(const ListLine&, const ListLine&) = default;
};

[[nodiscard]] std::string entitled(const shelf::Identity& one);

[[nodiscard]] std::string quoted(const shelf::Identity& one, const Lang& said);

[[nodiscard]] std::string headed(const Review& review, Section one, bool shown);

[[nodiscard]] std::string meant(const Review& review, Section one);

[[nodiscard]] talcite::ui::TableRow heading_row(const Review& review, Section one, bool shown);

[[nodiscard]] talcite::ui::TableRow item_row(const Review& review, std::size_t item, const talcite::ui::Skin& skin);

[[nodiscard]] std::string about_of(const Review& review, std::size_t item);

[[nodiscard]] std::string asked_of(const Review& review, std::size_t item);

[[nodiscard]] std::string fate_of(const Review& review, std::size_t item);

[[nodiscard]] std::string hint_of(const Review& review, std::size_t item);

[[nodiscard]] std::string refusal_said(Refusal why);

[[nodiscard]] std::string reported(const Review& review);

}
