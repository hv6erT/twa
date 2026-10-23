#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "talcite/diff.hpp"
#include "talcite/skin.hpp"
#include "talcite/table.hpp"
#include "twa/lang.hpp"
#include "twa/plan.hpp"

#include "meter.hpp"
#include "review.hpp"

namespace twa::ui {

struct ListLine {
    std::optional<Section> heading{};
    std::size_t item = 0;
    std::optional<std::size_t> file{};
    bool computing = false;
    std::optional<std::size_t> container{};
    bool folder = false;
    std::array<std::size_t, 4> order{};

    friend bool operator==(const ListLine&, const ListLine&) = default;
};

[[nodiscard]] std::string entitled(const shelf::Identity& one);

[[nodiscard]] std::string quoted(const shelf::Identity& one, const Lang& said);

[[nodiscard]] std::string headed(const Review& review, Section one);

[[nodiscard]] std::string meant(const Review& review, Section one);

[[nodiscard]] talcite::ui::TableRow heading_row(const Review& review, Section one);

[[nodiscard]] bool assembled(const shelf::Plan& plan, const shelf::Placement& one);

[[nodiscard]] talcite::ui::TableRow item_row(const Review& review, std::size_t item, const talcite::ui::Skin& skin, std::size_t beat);

[[nodiscard]] talcite::ui::TableRow container_row(const Review& review, const std::filesystem::path& folder,
                                                  const std::vector<std::size_t>& items, bool open, const talcite::ui::Skin& skin);

[[nodiscard]] std::array<std::string, 5> container_pane(const Review& review, const std::filesystem::path& folder,
                                                        const std::vector<std::size_t>& items);

[[nodiscard]] std::string about_of(const Review& review, std::size_t item);

[[nodiscard]] Inked sured_of(const Review& review, std::size_t item, const talcite::ui::Skin& skin, std::size_t beat);

[[nodiscard]] std::string asked_of(const Review& review, std::size_t item);

[[nodiscard]] std::string fate_of(const Review& review, std::size_t item);

[[nodiscard]] std::string hint_of(const Review& review, std::size_t item);

[[nodiscard]] std::string refusal_said(Refusal why);

[[nodiscard]] std::vector<talcite::ui::DiffRow> files_of(const Review& review, std::size_t item);

[[nodiscard]] talcite::ui::TableRow file_row(const Review& review, std::size_t item, std::size_t file, const talcite::ui::Skin& skin);

[[nodiscard]] talcite::ui::TableRow computing_row(const talcite::ui::Skin& skin, std::size_t beat);

[[nodiscard]] std::string unfolding_of(const Review& review, std::size_t item);

[[nodiscard]] std::pair<std::string, std::string> paths_of(const Review& review, std::size_t item, std::size_t file);

}
