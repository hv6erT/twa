#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "twa/card.hpp"

namespace twa::shelf {

struct Named {
    std::string title;
    Years years;
};

enum class Role { resolution, picture, codec, sound, source, service, language, edition, flag, size };

struct Tag {
    Role role = Role::flag;
    bool weak = false;
};

[[nodiscard]] Named titled(std::string_view given);

[[nodiscard]] std::vector<Named> readings(std::string_view name);

[[nodiscard]] Named reading(std::string_view name);

[[nodiscard]] std::optional<Tag> tag_of(std::string_view token);

[[nodiscard]] bool contentless(std::string_view name);

[[nodiscard]] bool release_only(std::string_view title);

[[nodiscard]] bool descriptive(std::string_view label);

[[nodiscard]] std::string untailed(std::string_view given);

[[nodiscard]] std::string spaced_title(std::string_view given);

[[nodiscard]] std::string unbracketed(std::string_view given);

}
