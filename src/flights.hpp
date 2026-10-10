#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <set>

#include "talcite/promise.hpp"

namespace twa::share {

class Flights {
public:
    [[nodiscard]] std::uint64_t opened();

    void held(std::uint64_t which, talcite::Promise<void> chain);

    void closed(std::uint64_t which);

private:
    std::mutex guard_;
    std::uint64_t numbered_ = 0;
    std::map<std::uint64_t, talcite::Promise<void>> held_;
    std::set<std::uint64_t> ended_;
};

}
