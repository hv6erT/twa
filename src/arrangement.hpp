#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/path.hpp"
#include "tal/port.hpp"
#include "tal/workspace.hpp"

#include "card.hpp"
#include "options.hpp"

namespace twa {

using tal::workspace::Arrangement;
using tal::workspace::layout_version;

[[nodiscard]] std::shared_ptr<Card> card_of(const tal::json::Value& record, tal::Port<tal::fs::Files> files, const std::shared_ptr<Options>& options);

[[nodiscard]] Arrangement arranged(const tal::json::Value& record, tal::Port<tal::fs::Files> files, const std::shared_ptr<Options>& options);

void keep_folder_cards(Arrangement& made, tal::Port<tal::fs::Files> files, const tal::Path& home, Sorting sorting);

}
