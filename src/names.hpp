#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

#include "twa/card.hpp"
#include "twa/convention.hpp"

namespace twa::shelf {

struct Named {
    std::string title;
    Years years;
};

struct Episodic {
    int season = 0;
    int number = 0;
    std::optional<int> through;
    std::string title;
    std::string before;
};

struct Packed {
    std::string before;
    int season = 0;
};

struct Sliced {
    std::string base;
    std::string label;
    std::optional<int> part;
    std::optional<int> parts;
    std::string piece;
    std::string whole;
    bool told = false;
    bool edition = false;
};

struct Numbered {
    int number = 0;
    std::string title;
};

struct Parting {
    std::string base;
    std::string part;
};

[[nodiscard]] Named titled(std::string_view given);

[[nodiscard]] std::string spelled(std::string_view given);

[[nodiscard]] bool portable(std::string_view name);

[[nodiscard]] std::optional<Named> scened(std::string_view given);

[[nodiscard]] bool tagged(std::string_view token);

[[nodiscard]] bool resolution(std::string_view token);

[[nodiscard]] bool edition(std::string_view label);

[[nodiscard]] std::string fitted(std::string_view given, std::size_t spare);

[[nodiscard]] std::optional<int> seasoned(std::string_view given, const Convention& how);

[[nodiscard]] std::string untailed(std::string_view given);

[[nodiscard]] std::optional<Episodic> episodic(std::string_view stem);

[[nodiscard]] std::optional<Packed> packed(std::string_view name);

[[nodiscard]] std::string coded(const Identity& episode);

[[nodiscard]] std::optional<Numbered> numbered(std::string_view stem);

[[nodiscard]] std::string marks(std::string_view name);

[[nodiscard]] std::string unmarked(std::string_view name);

[[nodiscard]] std::string identifiers(std::string_view name);

[[nodiscard]] bool pieced(std::string_view given);

[[nodiscard]] Sliced sliced(std::string_view stem, std::string_view folder);

[[nodiscard]] std::optional<int> disc_of(std::string_view name);

[[nodiscard]] std::optional<Parting> parting(std::string_view folder);

}
