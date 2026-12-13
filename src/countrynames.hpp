#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace twa {

struct CountryName {
    std::string code{};
    std::string polish{};
    std::string english{};
};

[[nodiscard]] const std::vector<CountryName>& country_names();

[[nodiscard]] std::string country_named(std::string_view code);

}
