#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "workspace/card.hpp"

namespace twa {

[[nodiscard]] std::shared_ptr<const workspace::Words> pane_words();

[[nodiscard]] std::string named_layout(std::string_view id);

}
