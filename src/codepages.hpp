#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace twa {

[[nodiscard]] std::string decoded_1250(std::string_view bytes);

[[nodiscard]] std::optional<std::string> encoded_1250(std::string_view text);

[[nodiscard]] std::string unmangled(std::string_view text);

}
