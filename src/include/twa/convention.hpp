#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "twa/card.hpp"

namespace twa::shelf {

enum class Realm : std::uint8_t { film, music, book };

[[nodiscard]] constexpr Kinds kinds(Realm one) {
    switch (one) {
        case Realm::film:
            return bit(Kind::movie) | bit(Kind::series) | bit(Kind::season) | bit(Kind::episode);
        case Realm::music:
            return bit(Kind::album) | bit(Kind::track);
        case Realm::book:
            return bit(Kind::book) | bit(Kind::cycle);
    }

    return 0;
}

[[nodiscard]] constexpr bool tidies(Realm one) { return one == Realm::film || one == Realm::music; }

enum class Layout : std::uint8_t { plex, jellyfin, emby, kodi, neutral };

enum class Tidy : std::uint8_t { plan, certain };

enum class Seasoned : std::uint8_t { inside, stamped, above };

struct Convention {
    Layout layout;
    std::string_view name;
    bool ranged;
    bool localized;
    std::string_view poster;
    std::string_view thumb;
    Seasoned seasons;
    std::string_view specials;
};

[[nodiscard]] std::span<const Convention> conventions();

[[nodiscard]] const Convention& convention(Layout one);

[[nodiscard]] std::span<const Realm> realms();

[[nodiscard]] std::string_view name_of(Realm one);

[[nodiscard]] std::optional<Realm> realm(std::string_view name);

[[nodiscard]] std::optional<Layout> layout(std::string_view name);

[[nodiscard]] std::string_view name_of(Tidy one);

[[nodiscard]] std::optional<Tidy> tidy(std::string_view name);

}
