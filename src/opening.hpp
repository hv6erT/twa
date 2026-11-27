#pragma once

#include <memory>

#include "tal/fs.hpp"
#include "tal/port.hpp"

#include "card.hpp"
#include "folder.hpp"

namespace twa {

[[nodiscard]] std::shared_ptr<Card> card_for(tal::Port<tal::fs::Files> files, const tal::fs::Entry& entry, Sorting sorting = {});

}
