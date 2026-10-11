#pragma once

#include <memory>
#include <optional>
#include <string>

#include "talcite/promise.hpp"
#include "twa/source.hpp"

namespace twa::ui {

struct Stocked {
    std::string id;
    std::string name;
    shelf::Stock stock{};
    bool known = true;
};

struct Restock {
    std::string id;
    std::string name;
    std::shared_ptr<shelf::Stocking> progress;
    talcite::Promise<shelf::Stock> running;
};

struct Restocks {
    std::optional<Restock> now{};
};

}
