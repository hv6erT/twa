#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/json.hpp"

#include "library.hpp"

namespace twa {

enum class ComicForm { alone, volume, issue, special };

struct Comic {
    std::string series{};
    std::optional<int> began{};
    ComicForm form = ComicForm::alone;
    std::string number{};
    std::string within{};
    std::string title{};
    std::optional<int> year{};

    friend bool operator==(const Comic&, const Comic&) = default;
};

struct ComicTold {
    std::string series{};
    std::string number{};
    std::string volume{};
    std::string title{};
    std::string format{};
    std::optional<int> year{};
    std::string reading{};
    std::string writer{};
    std::string artist{};
    std::string translator{};
    std::string publisher{};
    std::string language{};

    [[nodiscard]] bool manga() const { return reading == "Yes" || reading == "YesAndRightToLeft"; }

    friend bool operator==(const ComicTold&, const ComicTold&) = default;
};

enum class ComicField { title, series, number, volume, format, year, writer, artist, translator, publisher, language, reading };

struct ComicChange {
    ComicField field = ComicField::title;
    std::string was{};
    std::string as{};

    friend bool operator==(const ComicChange&, const ComicChange&) = default;
};

struct ComicPlace {
    std::string folder{};
    std::string stem{};

    friend bool operator==(const ComicPlace&, const ComicPlace&) = default;
};

struct ComicGaps {
    std::vector<std::pair<int, int>> volumes{};
    std::vector<std::pair<int, int>> issues{};
    std::vector<std::string> repeated{};

    [[nodiscard]] bool empty() const { return volumes.empty() && issues.empty() && repeated.empty(); }

    friend bool operator==(const ComicGaps&, const ComicGaps&) = default;
};

inline constexpr std::array<std::string_view, 5> comic_endings{"cbz", "cbr", "cb7", "cbt", "pdf"};

[[nodiscard]] bool comic(std::string_view name);

[[nodiscard]] bool comic_bound(std::string_view name);

[[nodiscard]] bool page(std::string_view name);

[[nodiscard]] std::string comic_number(std::string_view text);

[[nodiscard]] std::string series_key(std::string_view series);

[[nodiscard]] Comic comic_named(std::string_view name, std::string_view folder, int now);

[[nodiscard]] Comic series_named(std::string_view folder, int now);

[[nodiscard]] std::optional<ComicTold> comic_told(std::string_view text, int now);

[[nodiscard]] std::string comic_info_written(std::string_view text, const std::vector<ComicChange>& changes);

[[nodiscard]] std::string told_in(const ComicTold& told, ComicField field);

[[nodiscard]] std::vector<ComicChange> comic_changes(const ComicTold& told, const ComicTold& as);

[[nodiscard]] ComicTold told_as(const Comic& one, ComicTold told, Server server);

[[nodiscard]] tal::json::Value told_saved(const ComicTold& one);

[[nodiscard]] ComicTold told_kept(const tal::json::Value& record);

[[nodiscard]] tal::json::Value changes_saved(const std::vector<ComicChange>& all);

[[nodiscard]] std::vector<ComicChange> changes_kept(const tal::json::Value& record);

[[nodiscard]] bool volume_marked(std::string_view name);

[[nodiscard]] Comic agreed(Comic named, const ComicTold& told, bool marked);

[[nodiscard]] std::string comic_folder(const Comic& one, bool dated);

[[nodiscard]] ComicPlace comic_placed(const Comic& one, const std::string& folder);

[[nodiscard]] std::string number_said(const Comic& one);

[[nodiscard]] bool take_number(Comic& one, std::string_view text);

[[nodiscard]] bool same_number(const Comic& one, const Comic& other);

[[nodiscard]] ComicGaps comic_gaps(const std::vector<Comic>& held);

[[nodiscard]] std::string comic_written(const Comic& one);

[[nodiscard]] std::optional<Comic> comic_typed(std::string_view text, int now);

}
