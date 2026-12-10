#pragma once

#include <string>
#include <string_view>

namespace twa {

[[nodiscard]] std::string decoded_1250(std::string_view bytes);

[[nodiscard]] std::string unmangled(std::string_view text);

}
