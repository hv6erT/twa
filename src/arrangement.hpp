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

#include "card.hpp"
#include "options.hpp"

namespace twa {

struct Arrangement {
    std::vector<Deck> decks;
    std::string layout;
    std::size_t active = 1;
    std::vector<double> parts;
    bool newer = false;
};

inline constexpr std::int64_t layout_version = 1;

[[nodiscard]] std::shared_ptr<Card> card_of(const tal::json::Value& record, tal::Port<tal::fs::Files> files, const std::shared_ptr<Options>& options);

[[nodiscard]] Arrangement arranged(const tal::json::Value& record, tal::Port<tal::fs::Files> files, const std::shared_ptr<Options>& options);

void keep_folder_cards(Arrangement& made, tal::Port<tal::fs::Files> files, const tal::Path& home, Sorting sorting);

}
