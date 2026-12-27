#pragma once

#include <vector>

#include "tal/path.hpp"

#include "comics.hpp"

namespace twa {

struct ComicBinding {
    std::vector<ComicChange> says{};
    tal::Path kept{};
    tal::Path fresh{};

    friend bool operator==(const ComicBinding&, const ComicBinding&) = default;
};

}
