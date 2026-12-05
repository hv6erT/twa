#pragma once

#include <chrono>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace twa {

struct Toc {
    int first = 1;
    int last = 0;
    int leadout = 0;
    std::vector<int> offsets{};

    friend bool operator==(const Toc&, const Toc&) = default;
};

[[nodiscard]] std::string disc_id(const Toc& toc);

[[nodiscard]] std::optional<Toc> toc_of_log(std::string_view text);

[[nodiscard]] std::optional<Toc> toc_of_cue(std::string_view text, std::optional<std::chrono::milliseconds> length);

[[nodiscard]] std::string text_decoded(std::span<const std::byte> bytes);

}
