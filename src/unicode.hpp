#pragma once

#include <string>
#include <string_view>

namespace twa::unicode {

[[nodiscard]] std::string caseless(std::string_view text);

}
