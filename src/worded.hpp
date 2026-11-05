#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>
#include <utility>

namespace twa {

// The words under which enum values are stored (settings, library.json, mailboxes, the talk
// between computers), as tables of pairs. Both directions are read from the same table, so a word
// and its value cannot drift apart; what an unknown word or value means is the caller's to say,
// since each table has its own default.

// The value stored under `word`, or nothing for a word the table does not know.
template <typename Enum, std::size_t Much>
[[nodiscard]] constexpr std::optional<Enum> tabled_value(const std::array<std::pair<Enum, std::string_view>, Much>& table,
                                                         std::string_view word) {
    for (const auto& [one, name] : table)
        if (name == word) return one;

    return std::nullopt;
}

// The word for `which`, or nothing for a value the table does not hold.
template <typename Enum, std::size_t Much>
[[nodiscard]] constexpr std::optional<std::string_view> tabled_word(const std::array<std::pair<Enum, std::string_view>, Much>& table,
                                                                    Enum which) {
    for (const auto& [one, name] : table)
        if (one == which) return name;

    return std::nullopt;
}

}
