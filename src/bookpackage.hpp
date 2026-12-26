#pragma once

#include <string>

#include "tal/path.hpp"

namespace twa {

struct BookPackage {
    std::string title{};
    std::string author{};
    std::string series{};
    std::string volume{};
    tal::Path kept{};

    friend bool operator==(const BookPackage&, const BookPackage&) = default;
};

}
