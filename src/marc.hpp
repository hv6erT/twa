#pragma once

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "tal/json.hpp"

namespace twa {

class Marc {
public:
    using Subfields = std::vector<std::pair<char, std::string>>;

    explicit Marc(const tal::json::Value& record);

    [[nodiscard]] std::string control(const std::string& tag) const;

    [[nodiscard]] std::vector<const Subfields*> all(std::string_view tag) const;

    [[nodiscard]] std::string first(std::string_view tag, char code) const;

    [[nodiscard]] static std::string of(const Subfields& one, char code);

private:
    std::map<std::string, std::string> controls_;
    std::vector<std::pair<std::string, Subfields>> fields_;
};

[[nodiscard]] std::string unmarked_end(std::string text);

[[nodiscard]] std::string unstopped(std::string text);

[[nodiscard]] std::string forenames_first(const std::string& text);

}
