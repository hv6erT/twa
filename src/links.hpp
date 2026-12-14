#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "evidence.hpp"

namespace twa {

struct Link {
    Identity number{};
    std::string site{};
    std::optional<Form> form{};
    std::optional<int> season{};
    std::optional<int> episode{};
    std::string title{};
    std::optional<int> year{};
    bool music = false;

    friend bool operator==(const Link&, const Link&) = default;
};

[[nodiscard]] std::optional<Link> link_of(std::string_view typed);

[[nodiscard]] bool address_like(std::string_view typed);

[[nodiscard]] std::string site_of(std::string_view typed);

[[nodiscard]] std::string site_genitive(std::string_view site);

}
