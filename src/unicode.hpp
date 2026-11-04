#pragma once

#include <string>
#include <string_view>

namespace twa::unicode {

[[nodiscard]] std::string caseless(std::string_view text);

[[nodiscard]] std::string cased(std::string_view text);

[[nodiscard]] std::u32string bare(char32_t one);

[[nodiscard]] bool lettered(char32_t one);

}
