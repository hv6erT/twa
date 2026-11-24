#pragma once

#include <memory>

#include "tal/fs.hpp"
#include "tal/json.hpp"
#include "tal/node.hpp"
#include "tal/port.hpp"

#include "view.hpp"

namespace twa {

[[nodiscard]] std::shared_ptr<View> view_of(const tal::json::Value& record, tal::Port<tal::fs::Files> files);

[[nodiscard]] std::shared_ptr<tal::Node> arranged(const tal::json::Value& record, tal::Port<tal::fs::Files> files);

}
