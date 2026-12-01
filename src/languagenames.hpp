#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace twa {

struct LanguageName {
    std::string code;
    std::string terminology;
    std::string two;
    std::string polish;
    std::string english;
};

[[nodiscard]] const std::vector<LanguageName>& language_names();

[[nodiscard]] const LanguageName* language_known(std::string_view code);

[[nodiscard]] std::string language_named(std::string_view code);

[[nodiscard]] std::string language_tag(const LanguageName& one);

[[nodiscard]] std::vector<const LanguageName*> languages_matching(std::string_view typed);

}
