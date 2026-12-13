#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "evidence.hpp"

namespace twa {

// What the address of the page of a film, a series or an album tells, read from the address alone
// (`link_of`): the number of the work at its site (`number`, of the kind of the site; empty when
// the address names the work by a name only), the site as it is called, the form when the address
// tells it, the season and the episode of the page of an episode, the title and the year when the
// address spells them, and whether it is a page of music.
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
