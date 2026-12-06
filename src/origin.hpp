#pragma once

#include <optional>
#include <string_view>

#include "tal/meta.hpp"

namespace twa {

enum class Origin { remux, bluray, web_dl, web_rip, hdtv, dvd };

[[nodiscard]] std::optional<Origin> origin_of(const tal::meta::Description& one);

[[nodiscard]] std::string_view origin_named(Origin one);

}
